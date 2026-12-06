#ifndef ZEFITE_GP_FILES_UI_H
#define ZEFITE_GP_FILES_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/accessories.h"
#include "zefite/apps/app_sandbox.h"

#define GP_FILES_MAX_FILES   32U
#define GP_FILES_CONTENT_MAX 512U

typedef struct gp_user_file {
    bool active;
    char path[FILEMGR_PATH_MAX];
    char name[FILEMGR_NAME_MAX];
    uint8_t content[GP_FILES_CONTENT_MAX];
    size_t size_bytes;
} gp_user_file_t;

typedef struct gp_files_ui {
    bool initialized;
    char home_dir[FILEMGR_PATH_MAX];
    filemgr_app_t fm;
    app_sandbox_ctx_t sandbox;
    gp_user_file_t files[GP_FILES_MAX_FILES];
    uint32_t file_count;
    char status_message[96];
} gp_files_ui_t;

int gp_files_ui_init(gp_files_ui_t *ui, const char *username);
int gp_files_ui_sync_view(gp_files_ui_t *ui);

int gp_files_ui_create_write(gp_files_ui_t *ui,
                             const char *full_path,
                             const void *data,
                             size_t len,
                             bool overwrite_prompt_confirmed);

int gp_files_ui_read(gp_files_ui_t *ui,
                     const char *full_path,
                     void *out_buf,
                     size_t max_len,
                     size_t *out_len);

int gp_files_ui_move(gp_files_ui_t *ui,
                     const char *src_path,
                     const char *dst_path,
                     bool prompt_confirmed);

int gp_files_ui_delete(gp_files_ui_t *ui,
                       const char *full_path,
                       bool prompt_confirmed);

uint64_t gp_files_ui_total_user_bytes(const gp_files_ui_t *ui);

#endif /* ZEFITE_GP_FILES_UI_H */
