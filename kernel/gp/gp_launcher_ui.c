#include "zefite/gp/gp_launcher_ui.h"
#include "zefite/kstring.h"

static void register_cap_in_desktop_registry(const cap_manifest_t *cm) {
    if (!cm || cm->file_count == 0) {
        return;
    }
    const char *bin_path = NULL;
    for (uint16_t i = 0; i < cm->file_count; i++) {
        if (cm->files[i].role == CAP_FILE_BINARY) {
            bin_path = cm->files[i].path;
            break;
        }
    }
    if (!bin_path) {
        return;
    }

    if (app_registry_lookup_by_id(cm->cap_id) != NULL) {
        return;
    }

    app_manifest_t am;
    if (app_manifest_init_defaults(&am, cm->cap_id, cm->display_name[0] ? cm->display_name : cm->cap_id) != 0) {
        return;
    }
    kstrlcpy(am.binary_path, bin_path, sizeof(am.binary_path));
    ksnprintf(am.version, sizeof(am.version), "%u.%u.%u",
              cm->version.major, cm->version.minor, cm->version.patch);
    am.required_capabilities = cm->permissions.cap_rights_mask ? cm->permissions.cap_rights_mask : CAP_RIGHT_READ;
    app_registry_register(&am);
}

int gp_launcher_ui_init(gp_launcher_ui_t *ui) {
    if (!ui) {
        return -EINVAL;
    }
    kmemset(ui, 0, sizeof(*ui));
    ui->initialized = true;
    kstrlcpy(ui->last_error_msg, "Application launcher ready", sizeof(ui->last_error_msg));
    return 0;
}

int gp_launcher_ui_sync(gp_launcher_ui_t *ui,
                        const pkg_txn_store_t *store,
                        const app_launcher_t *launcher) {
    if (!ui || !ui->initialized || !store) {
        return -EINVAL;
    }
    ui->item_count = 0;
    kmemset(ui->items, 0, sizeof(ui->items));

    for (size_t i = 0; i < store->universe.installed_count && ui->item_count < GP_LAUNCHER_MAX_LISTED; i++) {
        const pkg_installed_cap_t *inst = &store->universe.installed[i];
        if (!inst->active) {
            continue;
        }
        register_cap_in_desktop_registry(&inst->manifest);
        const app_manifest_t *am = app_registry_lookup_by_id(inst->manifest.cap_id);
        if (!am) {
            continue;
        }
        gp_launcher_item_t *it = &ui->items[ui->item_count++];
        it->installed = true;
        kstrlcpy(it->app_id, am->app_id, sizeof(it->app_id));
        kstrlcpy(it->title, am->name, sizeof(it->title));
        kstrlcpy(it->binary_path, am->binary_path, sizeof(it->binary_path));
        if (launcher) {
            app_instance_t *run = app_launcher_get_instance_by_app_id(
                (app_launcher_t *)(uintptr_t)launcher, am->app_id);
            if (run && run->active && run->state == APP_STATE_RUNNING) {
                it->running = true;
                it->instance_id = run->instance_id;
            }
        }
    }
    return 0;
}

int gp_launcher_ui_install_app(gp_launcher_ui_t *ui,
                               cap_ui_state_t *cap_ui,
                               settings_app_t *settings,
                               pkg_txn_store_t *store,
                               const pkg_trust_store_t *trust_store,
                               const pkg_repo_cache_t *repo_cache,
                               const char *cap_id,
                               const pkg_archive_bundle_t *bundles,
                               size_t bundle_count,
                               const pkg_txn_options_t *opts,
                               app_launcher_t *launcher) {
    if (!ui || !cap_ui || !store || !trust_store || !cap_id || !bundles) {
        return -EINVAL;
    }
    pkg_txn_result_t res;
    int rc = cap_ui_execute_install(cap_ui, settings, store, trust_store, repo_cache,
                                    cap_id, bundles, bundle_count, opts, &res);
    if (rc != 0) {
        ksnprintf(ui->last_error_msg, sizeof(ui->last_error_msg), "App install failed (%d)", rc);
        return rc;
    }
    return gp_launcher_ui_sync(ui, store, launcher);
}

int gp_launcher_ui_launch_app(gp_launcher_ui_t *ui,
                              const pkg_txn_store_t *store,
                              app_launcher_t *launcher,
                              const char *app_id,
                              uint32_t *out_instance_id) {
    if (!ui || !ui->initialized || !store || !launcher || !app_id) {
        return -EINVAL;
    }

    const pkg_installed_cap_t *inst = pkg_resolver_find_installed(&store->universe, app_id);
    if (!inst || !inst->active) {
        kstrlcpy(ui->last_error_msg, "Launch denied: application not installed", sizeof(ui->last_error_msg));
        return -ENOENT;
    }

    register_cap_in_desktop_registry(&inst->manifest);
    const app_manifest_t *am = app_registry_lookup_by_id(app_id);
    if (!am || pkg_txn_find_live_file(store, am->binary_path) == NULL) {
        kstrlcpy(ui->last_error_msg, "Launch failed: application binary missing", sizeof(ui->last_error_msg));
        return -ENOENT;
    }

    uint32_t inst_id = 0;
    int rc = app_launcher_spawn(launcher, app_id, &inst_id);
    if (rc != 0) {
        ksnprintf(ui->last_error_msg, sizeof(ui->last_error_msg), "Launcher spawn error (%d)", rc);
        return rc;
    }
    if (out_instance_id) {
        *out_instance_id = inst_id;
    }
    ksnprintf(ui->last_error_msg, sizeof(ui->last_error_msg), "Launched %s (id=%u)", app_id, inst_id);
    return gp_launcher_ui_sync(ui, store, launcher);
}

int gp_launcher_ui_remove_app(gp_launcher_ui_t *ui,
                              cap_ui_state_t *cap_ui,
                              settings_app_t *settings,
                              pkg_txn_store_t *store,
                              const pkg_repo_cache_t *repo_cache,
                              app_launcher_t *launcher,
                              const char *cap_id,
                              const pkg_txn_remove_options_t *opts) {
    if (!ui || !cap_ui || !store || !cap_id) {
        return -EINVAL;
    }
    if (launcher) {
        app_instance_t *run = app_launcher_get_instance_by_app_id(launcher, cap_id);
        if (run && run->active) {
            app_launcher_terminate(launcher, run->instance_id, 0);
        }
    }
    pkg_txn_result_t res;
    int rc = cap_ui_execute_remove(cap_ui, settings, store, repo_cache, cap_id, opts, &res);
    if (rc != 0) {
        ksnprintf(ui->last_error_msg, sizeof(ui->last_error_msg), "App remove failed (%d)", rc);
        return rc;
    }
    app_registry_unregister(cap_id);
    return gp_launcher_ui_sync(ui, store, launcher);
}
