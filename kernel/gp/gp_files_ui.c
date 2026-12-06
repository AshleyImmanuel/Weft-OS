#include "zefite/gp/gp_files_ui.h"
#include "zefite/kstring.h"

static const char *extract_basename(const char *path) {
    const char *last = path;
    for (size_t i = 0; path[i] != '\0'; i++) {
        if (path[i] == '/' && path[i + 1] != '\0') {
            last = path + i + 1;
        }
    }
    return last;
}

static gp_user_file_t *find_file_slot(gp_files_ui_t *ui, const char *full_path) {
    for (size_t i = 0; i < GP_FILES_MAX_FILES; i++) {
        if (ui->files[i].active && kstrcmp(ui->files[i].path, full_path) == 0) {
            return &ui->files[i];
        }
    }
    return NULL;
}

int gp_files_ui_init(gp_files_ui_t *ui, const char *username) {
    if (!ui || !username || username[0] == '\0') {
        return -EINVAL;
    }
    kmemset(ui, 0, sizeof(*ui));
    ui->initialized = true;
    ksnprintf(ui->home_dir, sizeof(ui->home_dir), "/home/%s", username);

    filemgr_init(&ui->fm);
    kstrlcpy(ui->fm.current_path, ui->home_dir, sizeof(ui->fm.current_path));

    /* Bind sandbox strictly to user home directory (default-deny outside /home/<user>) */
    cap_manifest_t fm_manifest;
    cap_manifest_init_defaults(&fm_manifest, "org.zefite.filemgr", "Files", "org.zefite.official");
    fm_manifest.permissions.scopes = CAP_PERM_FILESYSTEM;
    fm_manifest.permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    kstrlcpy(fm_manifest.permissions.fs_write_paths, ui->home_dir,
             sizeof(fm_manifest.permissions.fs_write_paths));

    int rc = app_sandbox_create(&ui->sandbox, 200, &fm_manifest);
    if (rc != 0) {
        return rc;
    }
    app_sandbox_seal(&ui->sandbox);
    kstrlcpy(ui->status_message, "Profile file workspace ready", sizeof(ui->status_message));
    return gp_files_ui_sync_view(ui);
}

int gp_files_ui_sync_view(gp_files_ui_t *ui) {
    if (!ui || !ui->initialized) {
        return -EINVAL;
    }
    ui->fm.entry_count = 0;
    ui->file_count = 0;
    kmemset(ui->fm.entries, 0, sizeof(ui->fm.entries));

    for (size_t i = 0; i < GP_FILES_MAX_FILES; i++) {
        if (ui->files[i].active) {
            ui->file_count++;
            filemgr_add_entry(&ui->fm, ui->files[i].name,
                              (uint32_t)ui->files[i].size_bytes, FILEMGR_TYPE_FILE);
        }
    }
    return 0;
}

int gp_files_ui_create_write(gp_files_ui_t *ui,
                             const char *full_path,
                             const void *data,
                             size_t len,
                             bool overwrite_prompt_confirmed) {
    if (!ui || !ui->initialized || !full_path || (!data && len > 0) || len > GP_FILES_CONTENT_MAX) {
        return -EINVAL;
    }
    int rc = app_sandbox_broker_fs(&ui->sandbox, full_path, CAP_RIGHT_READ | CAP_RIGHT_WRITE, NULL);
    if (rc != 0) {
        kstrlcpy(ui->status_message, "Permission denied outside profile workspace", sizeof(ui->status_message));
        return rc;
    }

    gp_user_file_t *slot = find_file_slot(ui, full_path);
    if (slot != NULL && !overwrite_prompt_confirmed) {
        kstrlcpy(ui->status_message, "Confirmation required to overwrite existing file", sizeof(ui->status_message));
        return -EACCES;
    }
    if (!slot) {
        for (size_t i = 0; i < GP_FILES_MAX_FILES; i++) {
            if (!ui->files[i].active) {
                slot = &ui->files[i];
                break;
            }
        }
    }
    if (!slot) {
        return -ENOSPC;
    }

    kmemset(slot, 0, sizeof(*slot));
    slot->active = true;
    kstrlcpy(slot->path, full_path, sizeof(slot->path));
    kstrlcpy(slot->name, extract_basename(full_path), sizeof(slot->name));
    if (len > 0) {
        kmemcpy(slot->content, data, len);
    }
    slot->size_bytes = len;
    ksnprintf(ui->status_message, sizeof(ui->status_message), "Saved %s", slot->name);
    return gp_files_ui_sync_view(ui);
}

int gp_files_ui_read(gp_files_ui_t *ui,
                     const char *full_path,
                     void *out_buf,
                     size_t max_len,
                     size_t *out_len) {
    if (!ui || !ui->initialized || !full_path || !out_buf || !out_len) {
        return -EINVAL;
    }
    int rc = app_sandbox_broker_fs(&ui->sandbox, full_path, CAP_RIGHT_READ, NULL);
    if (rc != 0) {
        return rc;
    }
    gp_user_file_t *slot = find_file_slot(ui, full_path);
    if (!slot) {
        return -ENOENT;
    }
    if (max_len < slot->size_bytes) {
        return -ENOSPC;
    }
    if (slot->size_bytes > 0) {
        kmemcpy(out_buf, slot->content, slot->size_bytes);
    }
    *out_len = slot->size_bytes;
    return 0;
}

int gp_files_ui_move(gp_files_ui_t *ui,
                     const char *src_path,
                     const char *dst_path,
                     bool prompt_confirmed) {
    if (!ui || !ui->initialized || !src_path || !dst_path) {
        return -EINVAL;
    }
    int rc = app_sandbox_broker_fs(&ui->sandbox, src_path, CAP_RIGHT_READ | CAP_RIGHT_WRITE, NULL);
    if (rc != 0) {
        return rc;
    }
    rc = app_sandbox_broker_fs(&ui->sandbox, dst_path, CAP_RIGHT_READ | CAP_RIGHT_WRITE, NULL);
    if (rc != 0) {
        return rc;
    }

    gp_user_file_t *src = find_file_slot(ui, src_path);
    if (!src) {
        return -ENOENT;
    }
    gp_user_file_t *existing_dst = find_file_slot(ui, dst_path);
    if (existing_dst && existing_dst != src) {
        if (!prompt_confirmed) {
            return -EACCES;
        }
        kmemset(existing_dst, 0, sizeof(*existing_dst));
    }

    kstrlcpy(src->path, dst_path, sizeof(src->path));
    kstrlcpy(src->name, extract_basename(dst_path), sizeof(src->name));
    ksnprintf(ui->status_message, sizeof(ui->status_message), "Moved to %s", src->name);
    return gp_files_ui_sync_view(ui);
}

int gp_files_ui_delete(gp_files_ui_t *ui,
                       const char *full_path,
                       bool prompt_confirmed) {
    if (!ui || !ui->initialized || !full_path) {
        return -EINVAL;
    }
    int rc = app_sandbox_broker_fs(&ui->sandbox, full_path, CAP_RIGHT_WRITE, NULL);
    if (rc != 0) {
        return rc;
    }
    if (!prompt_confirmed) {
        kstrlcpy(ui->status_message, "Delete requires confirmation prompt", sizeof(ui->status_message));
        return -EACCES;
    }
    gp_user_file_t *slot = find_file_slot(ui, full_path);
    if (!slot) {
        return -ENOENT;
    }
    kmemset(slot, 0, sizeof(*slot));
    kstrlcpy(ui->status_message, "File deleted", sizeof(ui->status_message));
    return gp_files_ui_sync_view(ui);
}

uint64_t gp_files_ui_total_user_bytes(const gp_files_ui_t *ui) {
    if (!ui || !ui->initialized) {
        return 0;
    }
    uint64_t sum = 0;
    for (size_t i = 0; i < GP_FILES_MAX_FILES; i++) {
        if (ui->files[i].active) {
            sum += ui->files[i].size_bytes;
        }
    }
    return sum;
}
