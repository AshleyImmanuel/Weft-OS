#ifndef ZEFITE_BOOTMGR_INTERNAL_H
#define ZEFITE_BOOTMGR_INTERNAL_H

#include "zefite/bootmgr/bootmgr.h"
#include "zefite/kstring.h"

static inline bool bootmgr_safe_text_valid(const char *s, size_t max_len) {
    if (!s || s[0] == '\0') {
        return false;
    }
    const unsigned char *p = (const unsigned char *)s;
    size_t len = 0;
    while (p[len] != '\0') {
        unsigned char c = p[len];
        if (len + 1U >= max_len) {
            return false;
        }
        if (c < 0x20U || c == 0x7FU) {
            return false;
        }
        if (c >= 0xF0U && c <= 0xF4U) {
            return false;
        }
        if (c == 0xE2U && p[len + 1U] != '\0' && p[len + 2U] != '\0') {
            unsigned char b1 = p[len + 1U];
            if (b1 >= 0x98U && b1 <= 0x9EU) {
                return false;
            }
        }
        if (c == 0xEFU && p[len + 1U] == 0xB8U && p[len + 2U] == 0x8FU) {
            return false;
        }
        len++;
    }
    return true;
}

static inline void bootmgr_compute_entry_digest(const bootmgr_entry_t *e,
                                                uint8_t out[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    uint8_t active_u8 = e->active ? 1U : 0U;
    uint8_t prot_u8 = e->protected_external ? 1U : 0U;
    uint32_t kind_u32 = (uint32_t)e->os_kind;

    sha256_init(&ctx);
    sha256_update(&ctx, &active_u8, sizeof(active_u8));
    sha256_update(&ctx, &prot_u8, sizeof(prot_u8));
    sha256_update(&ctx, &e->entry_id, sizeof(e->entry_id));
    sha256_update(&ctx, &kind_u32, sizeof(kind_u32));
    sha256_update(&ctx, e->label, sizeof(e->label));
    sha256_update(&ctx, e->efi_path, sizeof(e->efi_path));
    sha256_update(&ctx, e->partition_uuid, sizeof(e->partition_uuid));
    sha256_update(&ctx, &e->os_version.major, sizeof(e->os_version.major));
    sha256_update(&ctx, &e->os_version.minor, sizeof(e->os_version.minor));
    sha256_update(&ctx, &e->os_version.patch, sizeof(e->os_version.patch));
    sha256_update(&ctx, &e->esp_footprint_bytes, sizeof(e->esp_footprint_bytes));
    sha256_final(&ctx, out);
}

static inline void bootmgr_compute_catalog_digest(const bootmgr_store_t *s,
                                                  uint8_t out[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    uint8_t mounted_u8 = s->esp_mounted ? 1U : 0U;
    uint8_t ro_u8 = s->esp_readonly ? 1U : 0U;

    sha256_init(&ctx);
    sha256_update(&ctx, &s->magic, sizeof(s->magic));
    sha256_update(&ctx, &s->schema_version, sizeof(s->schema_version));
    sha256_update(&ctx, &mounted_u8, sizeof(mounted_u8));
    sha256_update(&ctx, &ro_u8, sizeof(ro_u8));
    sha256_update(&ctx, &s->esp_capacity_bytes, sizeof(s->esp_capacity_bytes));
    sha256_update(&ctx, &s->esp_used_bytes, sizeof(s->esp_used_bytes));
    sha256_update(&ctx, &s->entry_count, sizeof(s->entry_count));
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        sha256_update(&ctx, s->entries[i].entry_sha256, SHA256_DIGEST_SIZE);
    }
    sha256_update(&ctx, s->boot_order, sizeof(s->boot_order));
    sha256_update(&ctx, &s->boot_order_count, sizeof(s->boot_order_count));
    sha256_update(&ctx, &s->default_entry_id, sizeof(s->default_entry_id));
    sha256_update(&ctx, &s->recovery_entry_id, sizeof(s->recovery_entry_id));
    sha256_update(&ctx, &s->prior_default_entry_id, sizeof(s->prior_default_entry_id));
    sha256_update(&ctx, s->prior_boot_order, sizeof(s->prior_boot_order));
    sha256_update(&ctx, &s->prior_boot_order_count, sizeof(s->prior_boot_order_count));
    sha256_final(&ctx, out);
}

static inline void bootmgr_compute_journal_digest(const bootmgr_journal_t *j,
                                                  uint8_t out[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    uint32_t st_u32 = (uint32_t)j->state;
    uint32_t op_u32 = (uint32_t)j->operation;
    uint8_t bk_u8 = j->has_backup ? 1U : 0U;

    sha256_init(&ctx);
    sha256_update(&ctx, &j->magic, sizeof(j->magic));
    sha256_update(&ctx, &j->txn_id, sizeof(j->txn_id));
    sha256_update(&ctx, &st_u32, sizeof(st_u32));
    sha256_update(&ctx, &op_u32, sizeof(op_u32));
    sha256_update(&ctx, &bk_u8, sizeof(bk_u8));
    sha256_update(&ctx, j->backup.catalog_sha256, SHA256_DIGEST_SIZE);
    sha256_final(&ctx, out);
}

static inline void bootmgr_seal_store_unlocked(bootmgr_store_t *s) {
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        bootmgr_compute_entry_digest(&s->entries[i], s->entries[i].entry_sha256);
    }
    bootmgr_compute_catalog_digest(s, s->catalog_sha256);
}

static inline void bootmgr_seal_journal_unlocked(bootmgr_journal_t *j,
                                                 bootmgr_txn_state_t state) {
    j->magic = BOOTMGR_JOURNAL_MAGIC;
    j->state = state;
    bootmgr_compute_journal_digest(j, j->journal_sha256);
}

static inline void bootmgr_capture_snapshot_unlocked(const bootmgr_store_t *s,
                                                     bootmgr_snapshot_t *out) {
    kmemset(out, 0, sizeof(*out));
    out->entry_count = s->entry_count;
    kmemcpy(out->entries, s->entries, sizeof(out->entries));
    kmemcpy(out->boot_order, s->boot_order, sizeof(out->boot_order));
    out->boot_order_count = s->boot_order_count;
    out->default_entry_id = s->default_entry_id;
    out->recovery_entry_id = s->recovery_entry_id;
    out->prior_default_entry_id = s->prior_default_entry_id;
    kmemcpy(out->prior_boot_order, s->prior_boot_order, sizeof(out->prior_boot_order));
    out->prior_boot_order_count = s->prior_boot_order_count;
    out->esp_used_bytes = s->esp_used_bytes;
    kmemcpy(out->catalog_sha256, s->catalog_sha256, SHA256_DIGEST_SIZE);
}

static inline void bootmgr_restore_snapshot_unlocked(bootmgr_store_t *s,
                                                     const bootmgr_snapshot_t *snap) {
    s->magic = BOOTMGR_STORE_MAGIC;
    s->schema_version = BOOTMGR_SCHEMA_VERSION;
    s->entry_count = snap->entry_count;
    kmemcpy(s->entries, snap->entries, sizeof(s->entries));
    kmemcpy(s->boot_order, snap->boot_order, sizeof(s->boot_order));
    s->boot_order_count = snap->boot_order_count;
    s->default_entry_id = snap->default_entry_id;
    s->recovery_entry_id = snap->recovery_entry_id;
    s->prior_default_entry_id = snap->prior_default_entry_id;
    kmemcpy(s->prior_boot_order, snap->prior_boot_order, sizeof(s->prior_boot_order));
    s->prior_boot_order_count = snap->prior_boot_order_count;
    s->esp_used_bytes = snap->esp_used_bytes;
    bootmgr_seal_store_unlocked(s);
}

static inline void bootmgr_begin_journal_unlocked(bootmgr_store_t *s,
                                                  bootmgr_op_kind_t op) {
    kmemset(&s->journal, 0, sizeof(s->journal));
    s->journal.txn_id = s->next_txn_id++;
    s->journal.operation = op;
    s->journal.has_backup = true;
    bootmgr_capture_snapshot_unlocked(s, &s->journal.backup);
    bootmgr_seal_journal_unlocked(&s->journal, BOOTMGR_TXN_PREPARED);
}

static inline void bootmgr_fill_result(bootmgr_txn_result_t *res,
                                       uint64_t txn_id,
                                       int rc,
                                       bootmgr_txn_state_t state,
                                       bool rolled_back,
                                       bool ext_ok,
                                       bool rec_ok,
                                       const char *msg) {
    if (!res) {
        return;
    }
    kmemset(res, 0, sizeof(*res));
    res->txn_id = txn_id;
    res->status_code = rc;
    res->final_state = state;
    res->rolled_back = rolled_back;
    res->existing_entries_preserved = ext_ok;
    res->recovery_route_preserved = rec_ok;
    if (msg) {
        kstrlcpy(res->summary, msg, sizeof(res->summary));
    }
}

static inline bool bootmgr_has_recovery_route_unlocked(const bootmgr_store_t *s) {
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        if (s->entries[i].active &&
            (s->entries[i].os_kind == BOOTMGR_OS_ZEFITE_RECOVERY ||
             s->entries[i].os_kind == BOOTMGR_OS_FIRMWARE_RECOVERY)) {
            return true;
        }
    }
    return false;
}

static inline bool bootmgr_external_preserved_unlocked(const bootmgr_store_t *s,
                                                       const bootmgr_snapshot_t *base) {
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        const bootmgr_entry_t *be = &base->entries[i];
        if (!be->active || !be->protected_external) {
            continue;
        }
        bool matched = false;
        for (uint32_t j = 0; j < BOOTMGR_MAX_ENTRIES; j++) {
            const bootmgr_entry_t *ce = &s->entries[j];
            if (ce->active &&
                ce->protected_external &&
                ce->entry_id == be->entry_id &&
                ce->os_kind == be->os_kind &&
                kstrcmp(ce->label, be->label) == 0 &&
                kstrcmp(ce->efi_path, be->efi_path) == 0 &&
                kstrcmp(ce->partition_uuid, be->partition_uuid) == 0 &&
                ce->esp_footprint_bytes == be->esp_footprint_bytes &&
                kmemcmp(ce->entry_sha256, be->entry_sha256, SHA256_DIGEST_SIZE) == 0) {
                matched = true;
                break;
            }
        }
        if (!matched) {
            return false;
        }
    }
    return true;
}

static inline int bootmgr_verify_integrity_unlocked(const bootmgr_store_t *s) {
    if (!s || s->magic != BOOTMGR_STORE_MAGIC || s->schema_version != BOOTMGR_SCHEMA_VERSION) {
        return -EBADMSG;
    }
    if (!s->esp_mounted || s->esp_capacity_bytes == 0U || s->esp_used_bytes > s->esp_capacity_bytes) {
        return -EILSEQ;
    }
    if (s->boot_order_count > BOOTMGR_MAX_ENTRIES || s->prior_boot_order_count > BOOTMGR_MAX_ENTRIES) {
        return -EILSEQ;
    }

    uint32_t active_count = 0;
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        uint8_t digest[SHA256_DIGEST_SIZE];
        bootmgr_compute_entry_digest(&s->entries[i], digest);
        if (kmemcmp(digest, s->entries[i].entry_sha256, SHA256_DIGEST_SIZE) != 0) {
            return -EILSEQ;
        }
        if (s->entries[i].active) {
            active_count++;
            if (!bootmgr_safe_text_valid(s->entries[i].label, BOOTMGR_LABEL_MAX) ||
                !bootmgr_safe_text_valid(s->entries[i].efi_path, BOOTMGR_PATH_MAX)) {
                return -EILSEQ;
            }
        }
    }
    if (active_count != s->entry_count) {
        return -EILSEQ;
    }

    uint8_t cat_digest[SHA256_DIGEST_SIZE];
    bootmgr_compute_catalog_digest(s, cat_digest);
    if (kmemcmp(cat_digest, s->catalog_sha256, SHA256_DIGEST_SIZE) != 0) {
        return -EILSEQ;
    }

    return 0;
}

static inline const bootmgr_entry_t *bootmgr_find_entry_unlocked(const bootmgr_store_t *s,
                                                                uint32_t entry_id) {
    if (entry_id == 0U) {
        return NULL;
    }
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        if (s->entries[i].active && s->entries[i].entry_id == entry_id) {
            return &s->entries[i];
        }
    }
    return NULL;
}

#endif /* ZEFITE_BOOTMGR_INTERNAL_H */
