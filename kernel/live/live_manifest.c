#include "zefite/live/live_manifest.h"
#include "zefite/live/usb_gpt.h"
#include "zefite/lib/kstring.h"

static uint32_t live_manifest_compute_crc(const live_usb_manifest_t *m) {
    return gpt_crc32(m, offsetof(live_usb_manifest_t, manifest_crc32));
}

void live_manifest_init(live_usb_manifest_t *m, const char *source_revision,
                        uint32_t timestamp, uint32_t flags) {
    if (!m) return;
    kmemset(m, 0, sizeof(*m));
    m->magic = LIVE_MANIFEST_MAGIC;
    m->version = LIVE_MANIFEST_VERSION;
    m->flags = flags;
    m->build_timestamp = timestamp;
    kstrlcpy(m->source_revision,
             (source_revision && source_revision[0]) ? source_revision : "zefite-0.1.0-live",
             sizeof(m->source_revision));
}

int live_manifest_finalize(live_usb_manifest_t *m) {
    if (!m) return -EINVAL;
    m->manifest_crc32 = live_manifest_compute_crc(m);
    return EOK;
}

int live_manifest_validate(const live_usb_manifest_t *m) {
    if (!m) {
        return -EINVAL;
    }
    if (m->magic != LIVE_MANIFEST_MAGIC || m->version != LIVE_MANIFEST_VERSION) {
        return -EBADMSG;
    }
    if (m->image_size_bytes == 0 || m->esp_sectors == 0 || m->root_sectors == 0) {
        return -EBADMSG;
    }
    if (m->efi_size_bytes == 0 || m->source_revision[0] == '\0') {
        return -EBADMSG;
    }
    if (m->esp_start_lba < GPT_FIRST_USABLE_LBA || m->root_start_lba <= m->esp_start_lba) {
        return -EBADMSG;
    }
    uint32_t expected_crc = live_manifest_compute_crc(m);
    if (m->manifest_crc32 != expected_crc) {
        return -EBADMSG;
    }
    return EOK;
}

static void write_hex_u32(uint32_t val, char out[9]) {
    const char *hex = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) {
        out[i] = hex[val & 0xFU];
        val >>= 4;
    }
    out[8] = '\0';
}

int live_manifest_serialize(const live_usb_manifest_t *m, char *buf,
                            size_t buf_size, size_t *out_len) {
    if (!m || !buf || buf_size == 0) {
        return -EINVAL;
    }
    int v_err = live_manifest_validate(m);
    if (v_err != EOK) {
        return v_err;
    }

    char efi_hex[SHA256_HEX_STRING_SIZE];
    char krn_hex[SHA256_HEX_STRING_SIZE];
    char root_hex[SHA256_HEX_STRING_SIZE];
    char crc_hex[9];
    sha256_to_hex(m->efi_sha256, efi_hex);
    sha256_to_hex(m->kernel_sha256, krn_hex);
    sha256_to_hex(m->root_fs_sha256, root_hex);
    write_hex_u32(m->manifest_crc32, crc_hex);

    int n = ksnprintf(buf, buf_size,
                      "MAGIC=ZFLM\n"
                      "VERSION=%u\n"
                      "FLAGS=%u\n"
                      "TIMESTAMP=%u\n"
                      "REVISION=%s\n"
                      "IMAGE_BYTES=%llu\n"
                      "ESP_START_LBA=%llu\n"
                      "ESP_SECTORS=%llu\n"
                      "ROOT_START_LBA=%llu\n"
                      "ROOT_SECTORS=%llu\n"
                      "EFI_BYTES=%llu\n"
                      "EFI_SHA256=%s\n"
                      "KERNEL_BYTES=%llu\n"
                      "KERNEL_SHA256=%s\n"
                      "ROOT_SHA256=%s\n"
                      "CRC32=%s\n",
                      m->version,
                      m->flags,
                      m->build_timestamp,
                      m->source_revision,
                      (unsigned long long)m->image_size_bytes,
                      (unsigned long long)m->esp_start_lba,
                      (unsigned long long)m->esp_sectors,
                      (unsigned long long)m->root_start_lba,
                      (unsigned long long)m->root_sectors,
                      (unsigned long long)m->efi_size_bytes,
                      efi_hex,
                      (unsigned long long)m->kernel_size_bytes,
                      krn_hex,
                      root_hex,
                      crc_hex);

    if (n < 0 || (size_t)n >= buf_size) {
        return -ENOSPC;
    }
    if (out_len) {
        *out_len = (size_t)n;
    }
    return EOK;
}

static int parse_u64_dec(const char *s, uint64_t *out) {
    if (!s || *s == '\0') return -EINVAL;
    uint64_t val = 0;
    while (*s != '\0') {
        if (*s < '0' || *s > '9') return -EINVAL;
        uint64_t digit = (uint64_t)(*s - '0');
        if (val > (UINT64_MAX - digit) / 10U) return -EINVAL;
        val = val * 10U + digit;
        s++;
    }
    *out = val;
    return EOK;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int parse_hex_bytes(const char *s, uint8_t *out, size_t byte_len) {
    if (!s || kstrlen(s) != byte_len * 2U) return -EINVAL;
    for (size_t i = 0; i < byte_len; i++) {
        int hi = hex_nibble(s[i * 2U]);
        int lo = hex_nibble(s[i * 2U + 1U]);
        if (hi < 0 || lo < 0) return -EINVAL;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return EOK;
}

static int parse_hex_u32(const char *s, uint32_t *out) {
    uint8_t b[4];
    if (parse_hex_bytes(s, b, 4) != EOK) return -EINVAL;
    *out = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
           ((uint32_t)b[2] << 8) | (uint32_t)b[3];
    return EOK;
}

int live_manifest_parse(const char *text, size_t len, live_usb_manifest_t *out) {
    if (!text || !out || len == 0) {
        return -EINVAL;
    }

    live_usb_manifest_t m;
    kmemset(&m, 0, sizeof(m));

    size_t pos = 0;
    char line[160];
    while (pos < len) {
        size_t l = 0;
        while (pos < len && text[pos] != '\n' && text[pos] != '\r') {
            if (l >= sizeof(line) - 1) return -E2BIG;
            line[l++] = text[pos++];
        }
        line[l] = '\0';
        while (pos < len && (text[pos] == '\n' || text[pos] == '\r')) pos++;

        if (l == 0) continue;

        char *eq = kstrchr(line, '=');
        if (!eq) return -EBADMSG;
        *eq = '\0';
        const char *key = line;
        const char *val = eq + 1;

        uint64_t u64 = 0;
        if (kstrcmp(key, "MAGIC") == 0) {
            if (kstrcmp(val, "ZFLM") != 0) return -EBADMSG;
            m.magic = LIVE_MANIFEST_MAGIC;
        } else if (kstrcmp(key, "VERSION") == 0) {
            if (parse_u64_dec(val, &u64) != EOK || u64 > UINT32_MAX) return -EBADMSG;
            m.version = (uint32_t)u64;
        } else if (kstrcmp(key, "FLAGS") == 0) {
            if (parse_u64_dec(val, &u64) != EOK || u64 > UINT32_MAX) return -EBADMSG;
            m.flags = (uint32_t)u64;
        } else if (kstrcmp(key, "TIMESTAMP") == 0) {
            if (parse_u64_dec(val, &u64) != EOK || u64 > UINT32_MAX) return -EBADMSG;
            m.build_timestamp = (uint32_t)u64;
        } else if (kstrcmp(key, "REVISION") == 0) {
            kstrlcpy(m.source_revision, val, sizeof(m.source_revision));
        } else if (kstrcmp(key, "IMAGE_BYTES") == 0) {
            if (parse_u64_dec(val, &m.image_size_bytes) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "ESP_START_LBA") == 0) {
            if (parse_u64_dec(val, &m.esp_start_lba) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "ESP_SECTORS") == 0) {
            if (parse_u64_dec(val, &m.esp_sectors) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "ROOT_START_LBA") == 0) {
            if (parse_u64_dec(val, &m.root_start_lba) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "ROOT_SECTORS") == 0) {
            if (parse_u64_dec(val, &m.root_sectors) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "EFI_BYTES") == 0) {
            if (parse_u64_dec(val, &m.efi_size_bytes) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "EFI_SHA256") == 0) {
            if (parse_hex_bytes(val, m.efi_sha256, SHA256_DIGEST_SIZE) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "KERNEL_BYTES") == 0) {
            if (parse_u64_dec(val, &m.kernel_size_bytes) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "KERNEL_SHA256") == 0) {
            if (parse_hex_bytes(val, m.kernel_sha256, SHA256_DIGEST_SIZE) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "ROOT_SHA256") == 0) {
            if (parse_hex_bytes(val, m.root_fs_sha256, SHA256_DIGEST_SIZE) != EOK) return -EBADMSG;
        } else if (kstrcmp(key, "CRC32") == 0) {
            if (parse_hex_u32(val, &m.manifest_crc32) != EOK) return -EBADMSG;
        } else {
            return -EBADMSG;
        }
    }

    int err = live_manifest_validate(&m);
    if (err != EOK) {
        return err;
    }
    *out = m;
    return EOK;
}

int live_manifest_verify_payloads(const live_usb_manifest_t *m,
                                  const uint8_t *efi_buf, size_t efi_size,
                                  const uint8_t *kernel_buf, size_t kernel_size) {
    int err = live_manifest_validate(m);
    if (err != EOK) {
        return err;
    }
    if (!efi_buf || efi_size != m->efi_size_bytes) {
        return -EBADMSG;
    }
    uint8_t efi_hash[SHA256_DIGEST_SIZE];
    sha256_hash(efi_buf, efi_size, efi_hash);
    if (kmemcmp(efi_hash, m->efi_sha256, SHA256_DIGEST_SIZE) != 0) {
        return -EBADMSG;
    }

    if (m->kernel_size_bytes > 0) {
        if (!kernel_buf || kernel_size != m->kernel_size_bytes) {
            return -EBADMSG;
        }
        uint8_t krn_hash[SHA256_DIGEST_SIZE];
        sha256_hash(kernel_buf, kernel_size, krn_hash);
        if (kmemcmp(krn_hash, m->kernel_sha256, SHA256_DIGEST_SIZE) != 0) {
            return -EBADMSG;
        }
    }
    return EOK;
}
