#include "zefite/apps/pkg_accounting.h"
#include "zefite/kstring.h"

static bool is_gp_base_class(cap_manifest_pack_class_t pclass) {
    return (pclass == CAP_PACK_BASE || pclass == CAP_PACK_MODE);
}

static bool file_owned_by_base(const pkg_txn_store_t *store, const char *owner_cap_id) {
    if (!store || !owner_cap_id || owner_cap_id[0] == '\0') {
        return false;
    }
    const pkg_installed_cap_t *inst = pkg_resolver_find_installed(&store->universe, owner_cap_id);
    if (!inst || !inst->active) {
        return false;
    }
    return is_gp_base_class(inst->manifest.pack_class);
}

int pkg_accounting_measure(const pkg_txn_store_t *store,
                           const pkg_repo_cache_t *repo_cache,
                           const image_manifest_info_t *image_info,
                           pkg_footprint_report_t *out_report) {
    if (!store || !out_report) {
        return -EINVAL;
    }
    kmemset(out_report, 0, sizeof(*out_report));

    for (size_t i = 0; i < store->universe.installed_count; i++) {
        const pkg_installed_cap_t *inst = &store->universe.installed[i];
        if (!inst->active) {
            continue;
        }
        uint64_t sz = inst->manifest.installed_size_bytes;
        switch (inst->manifest.pack_class) {
            case CAP_PACK_BASE:
            case CAP_PACK_MODE:
                out_report->gp_base_declared_bytes += sz;
                out_report->base_capability_count++;
                break;
            case CAP_PACK_OPTIONAL:
                out_report->optional_pack_bytes += sz;
                out_report->optional_capability_count++;
                break;
            case CAP_PACK_DRIVER_EXT:
                out_report->driver_ext_pack_bytes += sz;
                out_report->optional_capability_count++;
                break;
            case CAP_PACK_AI_PLATFORM:
                out_report->ai_platform_pack_bytes += sz;
                out_report->optional_capability_count++;
                break;
            default:
                out_report->optional_pack_bytes += sz;
                out_report->optional_capability_count++;
                break;
        }
    }

    for (size_t f = 0; f < PKG_TXN_MAX_FILES; f++) {
        const pkg_txn_file_slot_t *live = &store->live_files[f];
        if (live->active && file_owned_by_base(store, live->owner_cap_id)) {
            out_report->gp_base_live_file_bytes += live->size;
        }
    }

    for (size_t s = 0; s < store->journal.staged_file_count; s++) {
        if (store->journal.staged_files[s].active) {
            out_report->txn_staging_overhead_bytes += store->journal.staged_files[s].size;
        }
    }
    for (size_t b = 0; b < store->journal.backup_file_count; b++) {
        if (store->journal.backup_files[b].active) {
            out_report->txn_staging_overhead_bytes += store->journal.backup_files[b].size;
        }
    }

    if (repo_cache) {
        for (size_t i = 0; i < PKG_CACHE_MAX_ITEMS; i++) {
            if (repo_cache->items[i].in_use) {
                out_report->repo_cache_payload_bytes += repo_cache->items[i].payload_size;
            }
        }
    }

    if (image_info) {
        out_report->image_allocated_bytes = image_info->image_size_bytes;
        out_report->image_actual_kernel_bytes = (uint64_t)image_info->kernel_size_bytes;
    }

    out_report->all_optional_packs_total_bytes =
        out_report->optional_pack_bytes +
        out_report->driver_ext_pack_bytes +
        out_report->ai_platform_pack_bytes;

    /* Clean GP base measurement excludes optional packs, AI pack, and cache. */
    out_report->gp_clean_installed_total_bytes =
        out_report->gp_base_declared_bytes + out_report->image_allocated_bytes;

    out_report->within_gp_30gb_ceiling =
        (out_report->gp_clean_installed_total_bytes <= PKG_ACCOUNTING_GP_CEILING_BYTES);
    out_report->within_stage_a_5gib_target =
        (out_report->gp_clean_installed_total_bytes <= PKG_ACCOUNTING_STAGE_A_TARGET_BYTES);

    return 0;
}

int pkg_accounting_verify_clean_gp_budget(const pkg_footprint_report_t *report,
                                          uint64_t custom_ceiling_bytes) {
    if (!report) {
        return -EINVAL;
    }
    uint64_t ceiling = custom_ceiling_bytes ? custom_ceiling_bytes : PKG_ACCOUNTING_GP_CEILING_BYTES;
    if (report->gp_clean_installed_total_bytes > ceiling) {
        return -ENOSPC;
    }
    return 0;
}

int pkg_accounting_format_report(const pkg_footprint_report_t *report,
                                 char *out_buf,
                                 size_t buf_cap) {
    if (!report || !out_buf || buf_cap == 0) {
        return -EINVAL;
    }
    ksnprintf(out_buf, buf_cap,
              "GP_BASE=%lluB (img_alloc=%lluB kern=%lluB) OPTIONAL=%lluB AI=%lluB CACHE=%lluB",
              (unsigned long long)report->gp_clean_installed_total_bytes,
              (unsigned long long)report->image_allocated_bytes,
              (unsigned long long)report->image_actual_kernel_bytes,
              (unsigned long long)report->optional_pack_bytes,
              (unsigned long long)report->ai_platform_pack_bytes,
              (unsigned long long)report->repo_cache_payload_bytes);
    return 0;
}
