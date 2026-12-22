#include "zefite/bootmgr/bootmgr_efi_var.h"
#include "bootmgr_internal.h"

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint16_t get_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int validate_ascii(const char *s, size_t max_bytes, size_t *out_len) {
    if (!s || max_bytes == 0U) {
        return -EINVAL;
    }
    size_t len = 0U;
    while (len < max_bytes && s[len] != '\0') {
        if ((uint8_t)s[len] >= 0x80U) {
            return -EINVAL;
        }
        len++;
    }
    if (len == max_bytes) {
        return -EINVAL;
    }
    *out_len = len;
    return 0;
}

static int encode_utf16le_ascii(const char *s, size_t slen, uint8_t *out) {
    for (size_t i = 0U; i < slen; i++) {
        out[i * 2U] = (uint8_t)s[i];
        out[i * 2U + 1U] = 0U;
    }
    out[slen * 2U] = 0U;
    out[slen * 2U + 1U] = 0U;
    return 0;
}

static int decode_utf16le_ascii(const uint8_t *in,
                                size_t avail_bytes,
                                char *out,
                                size_t out_cap,
                                size_t *out_consumed) {
    if (!in || !out || !out_consumed || out_cap == 0U || avail_bytes < 2U) {
        return -EINVAL;
    }
    size_t pos = 0U;
    size_t out_idx = 0U;
    while (pos + 1U < avail_bytes) {
        uint16_t ch = get_le16(in + pos);
        pos += 2U;
        if (ch == 0U) {
            out[out_idx] = '\0';
            *out_consumed = pos;
            return 0;
        }
        if (ch >= 0x80U) {
            return -EINVAL;
        }
        if (out_idx + 1U >= out_cap) {
            return -ENOSPC;
        }
        out[out_idx++] = (char)(ch & 0x7FU);
    }
    return -EINVAL;
}

int bootmgr_efi_format_boot_name(uint32_t entry_id, char *out, size_t cap) {
    if (!out || cap < BOOTMGR_EFI_BOOT_NAME_LEN || entry_id > 0xFFFFU) {
        return -EINVAL;
    }
    static const char hex[] = "0123456789ABCDEF";
    out[0] = 'B';
    out[1] = 'o';
    out[2] = 'o';
    out[3] = 't';
    out[4] = hex[(entry_id >> 12) & 0xFU];
    out[5] = hex[(entry_id >> 8) & 0xFU];
    out[6] = hex[(entry_id >> 4) & 0xFU];
    out[7] = hex[entry_id & 0xFU];
    out[8] = '\0';
    return 0;
}

int bootmgr_efi_encode_load_option(const bootmgr_efi_load_option_t *opt,
                                   uint8_t *out_buf,
                                   size_t buf_cap,
                                   size_t *out_len) {
    if (!opt || !out_buf || !out_len) {
        return -EINVAL;
    }
    size_t label_len = 0U;
    size_t path_len = 0U;
    if (validate_ascii(opt->label, BOOTMGR_LABEL_MAX, &label_len) != 0 ||
        validate_ascii(opt->efi_path, BOOTMGR_PATH_MAX, &path_len) != 0 ||
        path_len == 0U) {
        return -EINVAL;
    }

    size_t desc_bytes = (label_len + 1U) * 2U;
    size_t path_bytes = (path_len + 1U) * 2U;
    size_t dp_node_len = 4U + path_bytes;
    size_t fp_list_len = dp_node_len + 4U; /* file path node + end-entire node */
    if (dp_node_len > 0xFFFFU || fp_list_len > 0xFFFFU) {
        return -EOVERFLOW;
    }
    size_t total = 6U + desc_bytes + fp_list_len;
    if (total > buf_cap) {
        return -ENOSPC;
    }

    put_le32(out_buf, opt->attributes);
    put_le16(out_buf + 4U, (uint16_t)fp_list_len);

    size_t off = 6U;
    (void)encode_utf16le_ascii(opt->label, label_len, out_buf + off);
    off += desc_bytes;

    /* Media Device Path / File Path node */
    out_buf[off + 0U] = BOOTMGR_EFI_DP_TYPE_MEDIA;
    out_buf[off + 1U] = BOOTMGR_EFI_DP_SUBTYPE_FILEPATH;
    put_le16(out_buf + off + 2U, (uint16_t)dp_node_len);
    off += 4U;
    (void)encode_utf16le_ascii(opt->efi_path, path_len, out_buf + off);
    off += path_bytes;

    /* End Entire Hardware Device Path node */
    out_buf[off + 0U] = BOOTMGR_EFI_DP_TYPE_END;
    out_buf[off + 1U] = BOOTMGR_EFI_DP_SUBTYPE_END_ALL;
    put_le16(out_buf + off + 2U, 4U);
    off += 4U;

    *out_len = off;
    return 0;
}

int bootmgr_efi_decode_load_option(const uint8_t *buf,
                                   size_t len,
                                   bootmgr_efi_load_option_t *out_opt) {
    if (!buf || !out_opt || len < 12U) {
        return -EINVAL;
    }
    kmemset(out_opt, 0, sizeof(*out_opt));

    out_opt->attributes = get_le32(buf);
    uint16_t fp_list_len = get_le16(buf + 4U);
    if (fp_list_len < 8U || (size_t)fp_list_len > len - 6U) {
        return -EINVAL;
    }

    size_t desc_avail = len - 6U - (size_t)fp_list_len;
    size_t desc_consumed = 0U;
    int rc = decode_utf16le_ascii(buf + 6U,
                                  desc_avail,
                                  out_opt->label,
                                  sizeof(out_opt->label),
                                  &desc_consumed);
    if (rc != 0 || desc_consumed != desc_avail) {
        return (rc != 0) ? rc : -EINVAL;
    }

    const uint8_t *dp = buf + 6U + desc_consumed;
    size_t dp_rem = (size_t)fp_list_len;
    if (dp_rem < 4U) {
        return -EINVAL;
    }
    uint8_t dp_type = dp[0];
    uint8_t dp_sub = dp[1];
    uint16_t dp_len = get_le16(dp + 2U);
    if (dp_type != BOOTMGR_EFI_DP_TYPE_MEDIA ||
        dp_sub != BOOTMGR_EFI_DP_SUBTYPE_FILEPATH ||
        dp_len < 6U ||
        (size_t)dp_len > dp_rem - 4U) {
        return -EINVAL;
    }

    size_t path_consumed = 0U;
    size_t path_avail = (size_t)dp_len - 4U;
    rc = decode_utf16le_ascii(dp + 4U,
                              path_avail,
                              out_opt->efi_path,
                              sizeof(out_opt->efi_path),
                              &path_consumed);
    if (rc != 0 || path_consumed != path_avail || out_opt->efi_path[0] == '\0') {
        return (rc != 0) ? rc : -EINVAL;
    }

    const uint8_t *end_node = dp + dp_len;
    size_t end_rem = dp_rem - (size_t)dp_len;
    if (end_rem != 4U ||
        end_node[0] != BOOTMGR_EFI_DP_TYPE_END ||
        end_node[1] != BOOTMGR_EFI_DP_SUBTYPE_END_ALL ||
        get_le16(end_node + 2U) != 4U) {
        return -EINVAL;
    }
    return 0;
}

int bootmgr_efi_encode_boot_order(const uint32_t *order,
                                  uint32_t count,
                                  uint8_t *out_buf,
                                  size_t buf_cap,
                                  size_t *out_len) {
    if (!out_buf || !out_len || count > BOOTMGR_MAX_ENTRIES) {
        return -EINVAL;
    }
    if (count > 0U && !order) {
        return -EINVAL;
    }
    size_t needed = (size_t)count * 2U;
    if (needed > buf_cap) {
        return -ENOSPC;
    }
    for (uint32_t i = 0U; i < count; i++) {
        if (order[i] > 0xFFFFU) {
            return -EINVAL;
        }
        put_le16(out_buf + ((size_t)i * 2U), (uint16_t)order[i]);
    }
    *out_len = needed;
    return 0;
}

int bootmgr_efi_decode_boot_order(const uint8_t *buf,
                                  size_t len,
                                  uint32_t *out_order,
                                  uint32_t max_count,
                                  uint32_t *out_count) {
    if (!out_order || !out_count || (len & 1U) != 0U) {
        return -EINVAL;
    }
    if (len > 0U && !buf) {
        return -EINVAL;
    }
    uint32_t count = (uint32_t)(len / 2U);
    if (count > max_count || count > BOOTMGR_MAX_ENTRIES) {
        return -ENOSPC;
    }
    for (uint32_t i = 0U; i < count; i++) {
        out_order[i] = get_le16(buf + ((size_t)i * 2U));
    }
    *out_count = count;
    return 0;
}

int bootmgr_efi_sync_store(bootmgr_store_t *store,
                           const bootmgr_efi_var_ops_t *ops,
                           void *ctx,
                           bootmgr_efi_sync_result_t *out_res) {
    if (!store || !ops || !ops->set_variable) {
        return -EINVAL;
    }
    bootmgr_efi_sync_result_t res;
    kmemset(&res, 0, sizeof(res));

    /* Verify store integrity and read-only policy before touching variables. */
    spinlock_acquire(&store->lock);
    int rc = bootmgr_verify_integrity_unlocked(store);
    if (rc != 0) {
        spinlock_release(&store->lock);
        res.status = rc;
        if (out_res) {
            *out_res = res;
        }
        return rc;
    }
    if (store->esp_readonly) {
        spinlock_release(&store->lock);
        res.status = -EROFS;
        if (out_res) {
            *out_res = res;
        }
        return -EROFS;
    }

    uint8_t prev_order[BOOTMGR_MAX_ENTRIES * 2U];
    size_t prev_order_len = 0U;
    uint32_t prev_order_attrs = 0U;
    bool have_prev_order = false;
    if (ops->get_variable &&
        ops->get_variable(ctx, "BootOrder", &prev_order_attrs,
                          prev_order, sizeof(prev_order), &prev_order_len) == 0) {
        have_prev_order = true;
    }

    char written_names[BOOTMGR_MAX_ENTRIES][BOOTMGR_EFI_BOOT_NAME_LEN];
    uint32_t written_count = 0U;
    uint8_t encoded[BOOTMGR_EFI_LOAD_OPT_MAX_BYTES];

    for (uint32_t i = 0U; i < BOOTMGR_MAX_ENTRIES; i++) {
        const bootmgr_entry_t *e = &store->entries[i];
        if (!e->active) {
            continue;
        }
        if (e->protected_external) {
            res.external_skipped++;
            continue;
        }

        char var_name[BOOTMGR_EFI_BOOT_NAME_LEN];
        rc = bootmgr_efi_format_boot_name(e->entry_id, var_name, sizeof(var_name));
        if (rc != 0) {
            break;
        }

        bootmgr_efi_load_option_t opt;
        kmemset(&opt, 0, sizeof(opt));
        opt.attributes = BOOTMGR_EFI_LOAD_OPT_ACTIVE;
        kstrlcpy(opt.label, e->label, sizeof(opt.label));
        kstrlcpy(opt.efi_path, e->efi_path, sizeof(opt.efi_path));

        size_t enc_len = 0U;
        rc = bootmgr_efi_encode_load_option(&opt, encoded, sizeof(encoded), &enc_len);
        if (rc != 0) {
            break;
        }

        rc = ops->set_variable(ctx, var_name, BOOTMGR_EFI_VAR_ATTR_BOOT, encoded, enc_len);
        if (rc != 0) {
            break;
        }
        kstrlcpy(written_names[written_count], var_name, BOOTMGR_EFI_BOOT_NAME_LEN);
        written_count++;
        res.entries_written++;
    }

    if (rc == 0) {
        uint8_t order_buf[BOOTMGR_MAX_ENTRIES * 2U];
        size_t order_len = 0U;
        rc = bootmgr_efi_encode_boot_order(store->boot_order,
                                           store->boot_order_count,
                                           order_buf,
                                           sizeof(order_buf),
                                           &order_len);
        if (rc == 0) {
            rc = ops->set_variable(ctx, "BootOrder", BOOTMGR_EFI_VAR_ATTR_BOOT,
                                   order_buf, order_len);
            if (rc == 0) {
                res.boot_order_written = true;
            }
        }
    }

    if (rc != 0) {
        /* Best-effort rollback: delete newly written Boot#### vars and restore BootOrder. */
        if (ops->delete_variable) {
            for (uint32_t i = 0U; i < written_count; i++) {
                (void)ops->delete_variable(ctx, written_names[i]);
            }
        }
        if (have_prev_order) {
            (void)ops->set_variable(ctx, "BootOrder", prev_order_attrs,
                                    prev_order, prev_order_len);
        }
        res.rolled_back = (written_count > 0U || have_prev_order);
    }

    spinlock_release(&store->lock);
    res.status = rc;
    if (out_res) {
        *out_res = res;
    }
    return rc;
}
