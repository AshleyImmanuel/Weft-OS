#include "zefite/apps/cap_ui.h"
#include "zefite/apps/pkg_preview.h"
#include "zefite/kstring.h"

int cap_ui_state_init(cap_ui_state_t *ui) {
    if (!ui) {
        return -EINVAL;
    }
    kmemset(ui, 0, sizeof(*ui));
    return 0;
}

int cap_ui_format_permissions(uint32_t scopes, char *out_buf, size_t buf_len) {
    if (!out_buf || buf_len == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';
    if (scopes == CAP_PERM_NONE) {
        kstrlcpy(out_buf, "none", buf_len);
        return 0;
    }

    static const struct {
        uint32_t bit;
        const char *label;
    } table[] = {
        { CAP_PERM_FILESYSTEM, "fs" },
        { CAP_PERM_NETWORK,    "net" },
        { CAP_PERM_DEVICE,     "dev" },
        { CAP_PERM_SERVICE,    "svc" },
        { CAP_PERM_ADMIN,      "admin" },
        { CAP_PERM_IPC,        "ipc" },
        { CAP_PERM_DISPLAY,    "disp" },
        { CAP_PERM_AI_BROKER,  "ai" }
    };

    bool first = true;
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if ((scopes & table[i].bit) != 0) {
            if (!first) {
                kstrlcat(out_buf, ",", buf_len);
            }
            kstrlcat(out_buf, table[i].label, buf_len);
            first = false;
        }
    }
    return 0;
}

static bool is_pack_installed(const pkg_txn_store_t *store, cap_manifest_pack_class_t pack_class) {
    for (size_t i = 0; i < store->universe.installed_count; i++) {
        const pkg_installed_cap_t *inst = &store->universe.installed[i];
        if (inst->active && inst->manifest.pack_class == pack_class) {
            return true;
        }
    }
    return false;
}

static int find_item_idx(const cap_ui_state_t *ui, const char *cap_id) {
    for (uint32_t i = 0; i < ui->item_count; i++) {
        if (ui->items[i].active && kstrcmp(ui->items[i].cap_id, cap_id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void populate_installed_item(cap_ui_item_t *item,
                                    const pkg_txn_store_t *store,
                                    const pkg_installed_cap_t *inst,
                                    const pkg_repo_cache_t *repo_cache) {
    const cap_manifest_t *m = &inst->manifest;
    kmemset(item, 0, sizeof(*item));
    item->active = true;
    kstrlcpy(item->cap_id, m->cap_id, sizeof(item->cap_id));
    kstrlcpy(item->display_name, m->display_name[0] ? m->display_name : m->cap_id,
             sizeof(item->display_name));
    item->pack_class = m->pack_class;
    item->installed = true;
    item->installed_version = m->version;
    item->available_version = m->version;
    item->dependency_count = m->dep_count;
    item->installed_delta_bytes = (int64_t)m->installed_size_bytes;
    item->permission_scopes = m->permissions.scopes;
    cap_ui_format_permissions(m->permissions.scopes, item->permission_summary,
                              sizeof(item->permission_summary));
    item->requires_reboot = m->permissions.requires_reboot_for_boundary;
    item->prompts_user_data = m->removal.prompt_user_data ||
                              (m->removal.behavior == CAP_REMOVAL_KEEP_USER_DATA);
    kstrlcpy(item->user_data_path, m->removal.user_data_path, sizeof(item->user_data_path));

    if (m->dep_count == 0) {
        kstrlcpy(item->dependency_summary, "none", sizeof(item->dependency_summary));
    } else {
        item->dependency_summary[0] = '\0';
        for (uint16_t d = 0; d < m->dep_count && d < 3; d++) {
            if (d > 0) {
                kstrlcat(item->dependency_summary, ",", sizeof(item->dependency_summary));
            }
            kstrlcat(item->dependency_summary, m->dependencies[d].cap_id, sizeof(item->dependency_summary));
        }
    }

    /* Check repository for upgrades and run remove dry-run preview for dependent blocking */
    if (repo_cache) {
        const pkg_repo_entry_t *best = NULL;
        if (pkg_repo_index_find_best(&repo_cache->index, m->cap_id, NULL,
                                     store->universe.host_arch,
                                     &store->universe.host_os_ver, &best) == 0 && best) {
            if (app_contract_version_compare(&best->version, &m->version) > 0) {
                item->update_available = true;
                item->available_version = best->version;
                item->download_size_bytes = best->download_size_bytes;
                item->installed_delta_bytes = (int64_t)best->installed_size_bytes -
                                              (int64_t)m->installed_size_bytes;
            }
        }
    }

    pkg_transaction_preview_t rm_preview;
    if (pkg_preview_remove(&store->universe, m->cap_id, false, true, 0, &rm_preview) != 0) {
        item->removal_blocked = true;
        if (rm_preview.conflict_cap_id[0] != '\0' || m->conflict_count > 0) {
            item->conflict_count = (rm_preview.conflict_cap_id[0] != '\0') ? 1U : m->conflict_count;
            kstrlcpy(item->conflict_reason, rm_preview.detail, sizeof(item->conflict_reason));
        }
    } else {
        if (rm_preview.requires_reboot) {
            item->requires_reboot = true;
        }
        if (rm_preview.requires_user_data_prompt) {
            item->prompts_user_data = true;
        }
        item->conflict_count = m->conflict_count;
    }
}

static void populate_available_item(cap_ui_item_t *item,
                                    const pkg_txn_store_t *store,
                                    const pkg_repo_entry_t *entry) {
    kmemset(item, 0, sizeof(*item));
    item->active = true;
    kstrlcpy(item->cap_id, entry->cap_id, sizeof(item->cap_id));
    kstrlcpy(item->display_name, entry->cap_id, sizeof(item->display_name));
    item->pack_class = CAP_PACK_OPTIONAL;
    item->installed = false;
    item->available_version = entry->version;
    item->download_size_bytes = entry->download_size_bytes;
    item->installed_delta_bytes = (int64_t)entry->installed_size_bytes;
    kstrlcpy(item->dependency_summary, "previewed-on-resolve", sizeof(item->dependency_summary));
    kstrlcpy(item->permission_summary, "declared-in-manifest", sizeof(item->permission_summary));

    /* Enrich from matching resolver candidate manifest if loaded into universe */
    for (size_t c = 0; c < store->universe.candidate_count; c++) {
        const cap_manifest_t *cm = &store->universe.candidates[c];
        if (kstrcmp(cm->cap_id, entry->cap_id) == 0) {
            kstrlcpy(item->display_name, cm->display_name[0] ? cm->display_name : cm->cap_id,
                     sizeof(item->display_name));
            item->pack_class = cm->pack_class;
            item->permission_scopes = cm->permissions.scopes;
            cap_ui_format_permissions(cm->permissions.scopes, item->permission_summary,
                                      sizeof(item->permission_summary));
            item->requires_reboot = cm->permissions.requires_reboot_for_boundary;
            item->conflict_count = cm->conflict_count;
            break;
        }
    }

    pkg_transaction_preview_t preview;
    int prc = pkg_preview_install(&store->universe, entry->cap_id, NULL, 0, &preview);
    if (prc == 0) {
        item->dependency_count = preview.install_count > 0 ? preview.install_count - 1 : 0;
        item->download_size_bytes = preview.total_download_bytes;
        item->installed_delta_bytes = preview.total_installed_delta_bytes;
        item->permission_scopes |= preview.combined_perm_scopes;
        if (item->permission_scopes != 0) {
            cap_ui_format_permissions(item->permission_scopes, item->permission_summary,
                                      sizeof(item->permission_summary));
        }
        item->requires_reboot = preview.requires_reboot;
        if (item->dependency_count == 0) {
            kstrlcpy(item->dependency_summary, "none", sizeof(item->dependency_summary));
        } else {
            ksnprintf(item->dependency_summary, sizeof(item->dependency_summary),
                      "%u deps", item->dependency_count);
        }
    } else {
        item->conflict_count = item->conflict_count > 0 ? item->conflict_count : 1U;
        kstrlcpy(item->conflict_reason,
                 preview.detail[0] ? preview.detail : "dependency or conflict failure",
                 sizeof(item->conflict_reason));
    }
}

int cap_ui_sync(cap_ui_state_t *ui,
                settings_app_t *settings,
                const pkg_txn_store_t *store,
                const pkg_repo_cache_t *repo_cache) {
    if (!ui || !store) {
        return -EINVAL;
    }

    uint32_t prev_sel = ui->selected_index;
    int prev_status = ui->last_action_status;
    char prev_msg[CAP_UI_SUMMARY_MAX];
    kstrlcpy(prev_msg, ui->last_action_message, sizeof(prev_msg));

    kmemset(ui, 0, sizeof(*ui));
    ui->last_action_status = prev_status;
    kstrlcpy(ui->last_action_message, prev_msg, sizeof(ui->last_action_message));
    ui->last_sync_txn_id = store->journal.txn_id;

    for (size_t i = 0; i < store->universe.installed_count; i++) {
        const pkg_installed_cap_t *inst = &store->universe.installed[i];
        if (!inst->active || ui->item_count >= CAP_UI_MAX_ITEMS) {
            continue;
        }
        populate_installed_item(&ui->items[ui->item_count], store, inst, repo_cache);
        ui->item_count++;
    }

    if (repo_cache) {
        for (size_t i = 0; i < repo_cache->index.entry_count; i++) {
            const pkg_repo_entry_t *e = &repo_cache->index.entries[i];
            if (ui->item_count >= CAP_UI_MAX_ITEMS) {
                continue;
            }
            if (find_item_idx(ui, e->cap_id) >= 0) {
                continue;
            }
            populate_available_item(&ui->items[ui->item_count], store, e);
            ui->item_count++;
        }
    }

    if (ui->item_count > 0) {
        ui->selected_index = prev_sel < ui->item_count ? prev_sel : 0;
    }

    if (settings) {
        settings->caps.general_purpose_enabled = true;
        settings->caps.ai_platform_enabled = is_pack_installed(store, CAP_PACK_AI_PLATFORM);
        settings_attach_cap_ui(settings, ui);
    }

    return 0;
}

int cap_ui_execute_install(cap_ui_state_t *ui,
                           settings_app_t *settings,
                           pkg_txn_store_t *store,
                           const pkg_trust_store_t *trust_store,
                           const pkg_repo_cache_t *repo_cache,
                           const char *cap_id,
                           const pkg_archive_bundle_t *bundles,
                           size_t bundle_count,
                           const pkg_txn_options_t *opts,
                           pkg_txn_result_t *out_result) {
    if (!ui || !store || !trust_store || !cap_id || !bundles || !out_result) {
        return -EINVAL;
    }

    for (size_t i = 0; i < bundle_count; i++) {
        int arc = pkg_resolver_add_candidate(&store->universe, &bundles[i].manifest);
        if (arc != 0 && arc != -EEXIST) {
            return arc;
        }
    }

    int rc = pkg_txn_apply_install(store, trust_store, cap_id, NULL,
                                   bundles, bundle_count, opts, out_result);
    ui->last_action_status = rc;
    ksnprintf(ui->last_action_message, sizeof(ui->last_action_message),
              rc == 0 ? "installed %s" : "install failed (%d)", cap_id, rc);

    int sync_rc = cap_ui_sync(ui, settings, store, repo_cache);
    return (rc != 0) ? rc : sync_rc;
}

int cap_ui_execute_remove(cap_ui_state_t *ui,
                          settings_app_t *settings,
                          pkg_txn_store_t *store,
                          const pkg_repo_cache_t *repo_cache,
                          const char *cap_id,
                          const pkg_txn_remove_options_t *opts,
                          pkg_txn_result_t *out_result) {
    if (!ui || !store || !cap_id || !out_result) {
        return -EINVAL;
    }

    int rc = pkg_txn_apply_remove(store, cap_id, opts, out_result);
    ui->last_action_status = rc;
    ksnprintf(ui->last_action_message, sizeof(ui->last_action_message),
              rc == 0 ? "removed %s" : "remove failed (%d)", cap_id, rc);

    int sync_rc = cap_ui_sync(ui, settings, store, repo_cache);
    return (rc != 0) ? rc : sync_rc;
}

int cap_ui_request_mode_toggle(cap_ui_state_t *ui,
                               settings_app_t *settings,
                               const pkg_txn_store_t *store,
                               cap_manifest_pack_class_t mode_pack,
                               bool enable) {
    if (!ui || !settings || !store) {
        return -EINVAL;
    }
    if (mode_pack != CAP_PACK_AI_PLATFORM) {
        return -EINVAL;
    }

    bool installed = is_pack_installed(store, mode_pack);
    if (enable && !installed) {
        ui->last_action_status = -ENOENT;
        kstrlcpy(ui->last_action_message,
                 "pack not installed; install pack before enabling mode",
                 sizeof(ui->last_action_message));
        return -ENOENT;
    }

    settings_set_ai_platform(settings, enable);
    ui->last_action_status = 0;
    return 0;
}

const cap_ui_item_t *cap_ui_find_item(const cap_ui_state_t *ui, const char *cap_id) {
    if (!ui || !cap_id) {
        return NULL;
    }
    int idx = find_item_idx(ui, cap_id);
    return idx >= 0 ? &ui->items[idx] : NULL;
}
