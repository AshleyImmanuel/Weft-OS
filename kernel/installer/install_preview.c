#include "zefite/installer/install_preview.h"
#include "zefite/kstring.h"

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

static uint64_t align_up_sectors(uint64_t bytes, uint32_t sector_size) {
    uint64_t raw_sectors = (bytes + (uint64_t)sector_size - 1ULL) / (uint64_t)sector_size;
    return ((raw_sectors + INSTALLER_ALIGN_SECTORS - 1ULL) / INSTALLER_ALIGN_SECTORS) * INSTALLER_ALIGN_SECTORS;
}

static void append_step(installer_plan_preview_t *pv,
                        installer_plan_op_t op,
                        uint32_t part_idx,
                        uint64_t start_lba,
                        uint64_t sectors,
                        bool destructive,
                        const char *desc) {
    if (pv->step_count >= INSTALLER_MAX_PLAN_STEPS) {
        return;
    }
    installer_plan_step_t *st = &pv->steps[pv->step_count++];
    st->op = op;
    st->partition_index = part_idx;
    st->start_lba = start_lba;
    st->sector_count = sectors;
    st->size_bytes = sectors * (uint64_t)pv->sector_size;
    st->destructive_to_existing = destructive;
    kstrlcpy(st->description, desc ? desc : "", sizeof(st->description));
}

static void seal_plan_digest(installer_plan_preview_t *pv) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    feed_u32_le(&ctx, (uint32_t)pv->status_code);
    feed_u32_le(&ctx, pv->feasible ? 1U : 0U);
    sha256_update(&ctx, pv->target_disk_id, kstrlen(pv->target_disk_id));
    feed_u32_le(&ctx, (uint32_t)pv->table_kind);
    feed_u32_le(&ctx, pv->sector_size);
    sha256_update(&ctx, pv->source_inventory_sha256, SHA256_DIGEST_SIZE);
    feed_u32_le(&ctx, pv->esp_reused ? 1U : 0U);
    feed_u32_le(&ctx, pv->esp_part_index);
    feed_u64_le(&ctx, pv->esp_start_lba);
    feed_u64_le(&ctx, pv->esp_sectors);
    feed_u32_le(&ctx, pv->zefite_part_index);
    feed_u64_le(&ctx, pv->zefite_start_lba);
    feed_u64_le(&ctx, pv->zefite_sectors);
    sha256_update(&ctx, pv->boot_entry_label, kstrlen(pv->boot_entry_label));
    feed_u64_le(&ctx, pv->total_required_bytes);
    feed_u32_le(&ctx, pv->risk_flags);
    feed_u32_le(&ctx, pv->step_count);
    for (uint32_t i = 0; i < pv->step_count; i++) {
        const installer_plan_step_t *st = &pv->steps[i];
        feed_u32_le(&ctx, (uint32_t)st->op);
        feed_u32_le(&ctx, st->partition_index);
        feed_u64_le(&ctx, st->start_lba);
        feed_u64_le(&ctx, st->sector_count);
    }
    sha256_final(&ctx, pv->plan_sha256);
}

static uint32_t find_next_free_part_index(const installer_disk_inventory_t *inv,
                                          uint32_t max_slots,
                                          int32_t reserved_slot) {
    for (uint32_t cand = 0U; cand < max_slots; cand++) {
        if ((int32_t)cand == reserved_slot) {
            continue;
        }
        bool used = false;
        for (uint32_t i = 0; i < inv->partition_count; i++) {
            if (inv->partitions[i].index == cand) {
                used = true;
                break;
            }
        }
        if (!used) {
            return cand;
        }
    }
    return max_slots;
}

int installer_plan_preview_build(const installer_disk_inventory_t *inv,
                                 const installer_plan_request_t *req,
                                 installer_plan_preview_t *out_preview) {
    if (!inv || !req || !out_preview) {
        return -EINVAL;
    }

    kmemset(out_preview, 0, sizeof(*out_preview));
    kstrlcpy(out_preview->target_disk_id, inv->disk_id, sizeof(out_preview->target_disk_id));
    out_preview->table_kind = inv->table_kind;
    out_preview->sector_size = inv->sector_size;
    kmemcpy(out_preview->source_inventory_sha256, inv->inventory_sha256, SHA256_DIGEST_SIZE);
    out_preview->available_contiguous_bytes = inv->largest_free_extent_bytes;
    kstrlcpy(out_preview->boot_entry_label,
             req->boot_label[0] != '\0' ? req->boot_label : "Zefite OS",
             sizeof(out_preview->boot_entry_label));

    if (req->target_disk_id[0] != '\0' && kstrcmp(req->target_disk_id, inv->disk_id) != 0) {
        out_preview->status_code = -EINVAL;
        kstrlcpy(out_preview->refusal_reason, "request target disk ID does not match inventory",
                 sizeof(out_preview->refusal_reason));
        seal_plan_digest(out_preview);
        return -EINVAL;
    }

    if (inv->sector_size != INSTALLER_SECTOR_SIZE || req->requested_root_bytes < INSTALLER_MIN_ROOT_BYTES) {
        out_preview->status_code = -EINVAL;
        kstrlcpy(out_preview->refusal_reason, "requested root size below minimum or bad sector size",
                 sizeof(out_preview->refusal_reason));
        seal_plan_digest(out_preview);
        return -EINVAL;
    }

    if (inv->has_encrypted) {
        out_preview->risk_flags |= INSTALLER_RISK_ENCRYPTED_PRESENT;
    }
    if (inv->ambiguous || !inv->safe_to_target) {
        out_preview->risk_flags |= INSTALLER_RISK_AMBIGUOUS_LAYOUT;
    }
    for (uint32_t i = 0; i < inv->partition_count; i++) {
        if (inv->partitions[i].flags & INSTALLER_PART_FLAG_FOREIGN_OS) {
            out_preview->foreign_os_part_count++;
        }
    }
    if (out_preview->foreign_os_part_count > 0U) {
        out_preview->risk_flags |= INSTALLER_RISK_FOREIGN_OS_PRESENT;
    }

    if (!req->preserve_existing_os && out_preview->foreign_os_part_count > 0U) {
        out_preview->status_code = -EPERM;
        kstrlcpy(out_preview->refusal_reason, "non-dualboot overwrite of foreign OS refused",
                 sizeof(out_preview->refusal_reason));
        seal_plan_digest(out_preview);
        return -EPERM;
    }

    if (inv->has_zefite_part) {
        out_preview->status_code = -EEXIST;
        kstrlcpy(out_preview->refusal_reason, "Zefite partition already present on target disk",
                 sizeof(out_preview->refusal_reason));
        seal_plan_digest(out_preview);
        return -EEXIST;
    }

    bool need_new_esp = !inv->has_esp;
    if (need_new_esp) {
        out_preview->risk_flags |= INSTALLER_RISK_NO_EXISTING_ESP;
        if (!req->create_esp_if_missing) {
            out_preview->status_code = -ENOENT;
            kstrlcpy(out_preview->refusal_reason, "no ESP found and create_esp_if_missing disabled",
                     sizeof(out_preview->refusal_reason));
            seal_plan_digest(out_preview);
            return -ENOENT;
        }
        if (req->requested_esp_bytes != 0ULL && req->requested_esp_bytes < INSTALLER_MIN_ESP_BYTES) {
            out_preview->status_code = -EINVAL;
            kstrlcpy(out_preview->refusal_reason, "requested ESP size below minimum",
                     sizeof(out_preview->refusal_reason));
            seal_plan_digest(out_preview);
            return -EINVAL;
        }
    }

    uint64_t root_sectors = align_up_sectors(req->requested_root_bytes, inv->sector_size);
    uint64_t esp_bytes_req = need_new_esp
                                 ? (req->requested_esp_bytes ? req->requested_esp_bytes : INSTALLER_DEFAULT_ESP_BYTES)
                                 : 0ULL;
    uint64_t esp_sectors = need_new_esp ? align_up_sectors(esp_bytes_req, inv->sector_size) : 0ULL;
    uint64_t total_req_sectors = root_sectors + esp_sectors;
    uint64_t total_req_bytes = total_req_sectors * (uint64_t)inv->sector_size;
    out_preview->total_required_bytes = total_req_bytes;

    int val_rc = installer_inventory_validate_target(inv, total_req_bytes);
    if (val_rc != EOK) {
        out_preview->status_code = val_rc;
        if (val_rc == -ENOSPC) {
            out_preview->risk_flags |= INSTALLER_RISK_INSUFFICIENT_SPACE;
            kstrlcpy(out_preview->refusal_reason, "insufficient contiguous unallocated space",
                     sizeof(out_preview->refusal_reason));
        } else {
            kstrlcpy(out_preview->refusal_reason,
                     inv->hazard_reason[0] ? inv->hazard_reason : "target disk rejected by inventory safety gate",
                     sizeof(out_preview->refusal_reason));
        }
        seal_plan_digest(out_preview);
        return val_rc;
    }

    /* Check partition slot capacity */
    uint32_t max_slots = (inv->table_kind == INSTALLER_TABLE_MBR) ? (uint32_t)MBR_MAX_PARTITIONS : INSTALLER_MAX_PARTITIONS;
    uint32_t new_parts_needed = need_new_esp ? 2U : 1U;
    if (inv->partition_count + new_parts_needed > max_slots) {
        out_preview->status_code = -ENOSPC;
        out_preview->risk_flags |= INSTALLER_RISK_INSUFFICIENT_SPACE;
        kstrlcpy(out_preview->refusal_reason, "insufficient partition table entry slots",
                 sizeof(out_preview->refusal_reason));
        seal_plan_digest(out_preview);
        return -ENOSPC;
    }

    /* Deterministic best-fit contiguous extent selection */
    int best_idx = -1;
    for (uint32_t i = 0; i < inv->free_extent_count; i++) {
        if (inv->free_extents[i].sector_count >= total_req_sectors) {
            if (best_idx < 0 ||
                inv->free_extents[i].sector_count < inv->free_extents[best_idx].sector_count) {
                best_idx = (int)i;
            }
        }
    }
    if (best_idx < 0) {
        out_preview->status_code = -ENOSPC;
        out_preview->risk_flags |= INSTALLER_RISK_INSUFFICIENT_SPACE;
        kstrlcpy(out_preview->refusal_reason, "no single contiguous free extent satisfies request",
                 sizeof(out_preview->refusal_reason));
        seal_plan_digest(out_preview);
        return -ENOSPC;
    }

    const installer_free_extent_t *ext = &inv->free_extents[best_idx];
    out_preview->selected_extent_start_lba = ext->start_lba;
    out_preview->selected_extent_sectors = ext->sector_count;

    uint64_t cursor_lba = ext->start_lba;
    int32_t esp_reserved_slot = -1;
    if (need_new_esp) {
        uint32_t esp_slot = find_next_free_part_index(inv, max_slots, -1);
        if (esp_slot >= max_slots) {
            out_preview->status_code = -ENOSPC;
            kstrlcpy(out_preview->refusal_reason, "no free partition slot for ESP",
                     sizeof(out_preview->refusal_reason));
            seal_plan_digest(out_preview);
            return -ENOSPC;
        }
        esp_reserved_slot = (int32_t)esp_slot;
        out_preview->esp_reused = false;
        out_preview->esp_part_index = esp_slot;
        out_preview->esp_start_lba = cursor_lba;
        out_preview->esp_sectors = esp_sectors;
        cursor_lba += esp_sectors;
        append_step(out_preview, INSTALLER_OP_CREATE_ESP_PARTITION, esp_slot,
                    out_preview->esp_start_lba, esp_sectors, false,
                    "Create EFI System Partition in unallocated space");
    } else {
        const installer_partition_info_t *esp = &inv->partitions[inv->esp_part_index];
        out_preview->esp_reused = true;
        out_preview->esp_part_index = esp->index;
        out_preview->esp_start_lba = esp->start_lba;
        out_preview->esp_sectors = esp->sector_count;
        append_step(out_preview, INSTALLER_OP_VERIFY_EXISTING_ESP, esp->index,
                    esp->start_lba, esp->sector_count, false,
                    "Verify and preserve existing EFI System Partition");
    }

    uint32_t zef_slot = find_next_free_part_index(inv, max_slots, esp_reserved_slot);
    if (zef_slot >= max_slots) {
        out_preview->status_code = -ENOSPC;
        kstrlcpy(out_preview->refusal_reason, "no free partition slot for Zefite root",
                 sizeof(out_preview->refusal_reason));
        seal_plan_digest(out_preview);
        return -ENOSPC;
    }

    out_preview->zefite_part_index = zef_slot;
    out_preview->zefite_start_lba = cursor_lba;
    out_preview->zefite_sectors = root_sectors;
    out_preview->zefite_bytes = root_sectors * (uint64_t)inv->sector_size;

    append_step(out_preview, INSTALLER_OP_CREATE_ZEFITE_PARTITION, zef_slot,
                out_preview->zefite_start_lba, root_sectors, false,
                "Create Zefite root partition in unallocated space");
    append_step(out_preview, INSTALLER_OP_STAGE_EXT2_LAYOUT, zef_slot,
                out_preview->zefite_start_lba, root_sectors, false,
                "Stage Zefite root filesystem metadata");
    append_step(out_preview, INSTALLER_OP_REGISTER_BOOT_ENTRY, out_preview->esp_part_index,
                out_preview->esp_start_lba, out_preview->esp_sectors, false,
                "Add non-destructive Zefite boot entry preserving existing OS");

    out_preview->risk_flags |= INSTALLER_RISK_PARTITION_TABLE_WRITE |
                               INSTALLER_RISK_ESP_MODIFICATION |
                               INSTALLER_RISK_BOOT_ENTRY_ADD;

    ksnprintf(out_preview->risk_summary, sizeof(out_preview->risk_summary),
              "table=%s foreign_os=%u esp=%s req_bytes=%llu avail_bytes=%llu",
              (inv->table_kind == INSTALLER_TABLE_GPT) ? "GPT" : "MBR",
              out_preview->foreign_os_part_count,
              out_preview->esp_reused ? "reuse" : "create",
              (unsigned long long)out_preview->total_required_bytes,
              (unsigned long long)out_preview->available_contiguous_bytes);

    out_preview->status_code = EOK;
    out_preview->feasible = true;
    seal_plan_digest(out_preview);
    return EOK;
}

int installer_plan_preview_format(const installer_plan_preview_t *preview,
                                  char *out_buf,
                                  size_t buf_cap,
                                  size_t *out_len) {
    if (!preview || !out_buf || buf_cap == 0U) {
        return -EINVAL;
    }
    int n = ksnprintf(out_buf, buf_cap,
                      "disk=%s feasible=%s status=%d steps=%u root_lba=%llu(%llu) esp=%s(%u) risks=0x%x",
                      preview->target_disk_id,
                      preview->feasible ? "yes" : "no",
                      preview->status_code,
                      preview->step_count,
                      (unsigned long long)preview->zefite_start_lba,
                      (unsigned long long)preview->zefite_sectors,
                      preview->esp_reused ? "reuse" : "create",
                      preview->esp_part_index,
                      preview->risk_flags);
    if (out_len) {
        *out_len = (n > 0) ? (size_t)n : 0U;
    }
    return EOK;
}
